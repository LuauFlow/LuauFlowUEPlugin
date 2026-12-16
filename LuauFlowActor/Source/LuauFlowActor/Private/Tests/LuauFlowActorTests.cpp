// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#if WITH_DEV_AUTOMATION_TESTS

#include "Async/Async.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "LuauFlowActorSubsystem.h"
#include "LuauFlowActorTestComponent.h"
#include "LuauFlowAnimInstance.h"
#include "LuauFlowSettings.h"
#include "LuauFlowSubsystem.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Net/UnrealNetwork.h"
#include "Serialization/BitReader.h"
#include "Serialization/BitWriter.h"
#include "luauflow/generated/CorePresentation.buffer.gen.hpp"
#include "luauflow/generated/CoreRealtime.buffer.gen.hpp"

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowActorTestComponent)

namespace
{
constexpr EAutomationTestFlags ActorTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;
namespace Core = lf::gen::Core;
namespace Realtime = lf::gen::CoreRealtime;
namespace Presentation = lf::gen::CorePresentation;

constexpr TCHAR MovementModule[] = TEXT("@actor-test/Movement");
constexpr TCHAR MovementScript[] = TEXT(R"lua(
local boot = require("@luauflow/boot")
local LF = require("@luauflow/core")
local Actions = require("@luauflow/actions")
local HFSM = require("@luauflow/hfsm")
local Entity = require("@luauflow/entity")
local Step = require("@luauflow/step")
local Core = require("@luauflow-gen/Core.buffer.gen")
local despawns = 0
Entity.onDespawn(function() despawns += 1 end)
if LF.query.actorTestPause then
    Step.onPostStep(LF.query.actorTestPause)
end

HFSM.register(LF.name("@actor-test/Movement"), HFSM.define({
    name = "ActorMovement", initial = "Active", stateNames = {"Active"}, states = {
        Active = {
            on = { Signal = function(ctx)
                assert(Actions.stopMove(ctx))
            end },
            run = function(ctx)
                if ctx.spawnFlags == 1 then
                    assert(LF.requestDespawn(ctx, 2) and LF.requestDespawn(ctx, 2))
                elseif ctx.spawnFlags == 2 then
                    assert(LF.query.isValid(ctx.handle) and not LF.query.isValid(0))
                    assert(LF.query.getPosition(ctx.id) == vector.create(7, 8, 9))
                    assert(LF.query.getPosition(0) == nil and LF.query.distance(ctx.id, 0) == nil)
                    local number, text = LF.query.actorTestExtension(12)
                    assert(LF.query.distance(ctx.id, ctx.id) == 0 and number == 17 and text == "query\000result")
                elseif ctx.spawnFlags == 4 then
                    assert(LF.requestDespawn(ctx, 30 + despawns))
                    return
                end
                local result = Actions.moveTo(ctx, vector.create(10, 20, 30), 1, 3)
                if ctx.spawnFlags == 5 then
                    assert(result == Core.ActionResult.Cancelled)
                else
                    assert(LF.requestDespawn(ctx, 10 + result))
                end
            end,
        },
    },
}))
return boot
)lua");

constexpr TCHAR MirrorModule[] = TEXT("@actor-test/Mirror");
constexpr TCHAR MirrorScript[] = TEXT(R"lua(
local boot = require("@luauflow/boot")
local HFSM = require("@luauflow/hfsm")
local LF = require("@luauflow/core")
local Mirror = require("@luauflow/presentation")
HFSM.register(LF.name("@actor-test/Mirror"), HFSM.define({
    name = "ActorMirror", initial = "Active", stateNames = {"Active"}, states = { Active = {
        on = { Signal = function(ctx, payload)
            Mirror.setLookAt(ctx, payload.Other)
            Mirror.setStance(ctx, payload.Param)
            Mirror.setFlag(ctx, Mirror.Flags.Moving, true)
            Mirror.setFlag(ctx, Mirror.Flags.Interacting, true)
            Mirror.beginActiveAction(ctx, 1, payload.Param)
        end },
    } },
}))
return boot
)lua");

struct FActorTestScript
{
    explicit FActorTestScript(const TCHAR* Source)
        : Directory(FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()))
        , Path(Directory / (TEXT("LuauFlowActor-") + FGuid::NewGuid().ToString() + TEXT(".luau")))
        , Entry(TEXT("@actor-test/") + FPaths::GetBaseFilename(Path))
        , bSaved(FFileHelper::SaveStringToFile(Source, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
    {
    }

    ~FActorTestScript()
    {
        IFileManager::Get().Delete(*Path, false, true, true);
    }

    const FString Directory;
    const FString Path;
    const FString Entry;
    const bool bSaved;
};

class FActorTestDriver final : public ILuauFlowStepDriver
{
public:
    ELuauFlowStepDriver GetDriverMode() const override { return ELuauFlowStepDriver::ExternalLogicFrame; }
    uint64 GetDriverId() const override { return 2; }
    void OnSelected(ULuauFlowSubsystem* InFlow, FLuauFlowStepDriverToken InToken) override
    {
        Flow = InFlow;
        Token = MoveTemp(InToken);
    }
    void OnDeselected() override
    {
        Flow = nullptr;
        Token = {};
    }
    bool Step()
    {
        return Flow && Flow->ExecuteStep(Token, Frame++, 0.016);
    }

private:
    ULuauFlowSubsystem* Flow = nullptr;
    FLuauFlowStepDriverToken Token;
    uint32 Frame = 1;
};

struct FActorTestWorld
{
    explicit FActorTestWorld(ENetMode NetMode = NM_Standalone)
    {
        const auto Values = UWorld::InitializationValues().InitializeScenes(false).CreatePhysicsScene(false)
            .CreateNavigation(false).CreateAISystem(false).ShouldSimulatePhysics(false);
#if WITH_EDITOR
        World = UWorld::CreateWorld(EWorldType::PIE, false, NAME_None, nullptr, true,
            ERHIFeatureLevel::Num, &Values, /*bInSkipInitWorld=*/true);
        World->SetPlayInEditorInitialNetMode(NetMode);
        World->InitWorld(Values);
#else
        World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Values);
#endif
        GEngine->CreateNewWorldContext(World->WorldType).SetCurrentWorld(World);
        Flow = World->GetSubsystem<ULuauFlowSubsystem>();
        Actors = World->GetSubsystem<ULuauFlowActorSubsystem>();
    }

    ~FActorTestWorld()
    {
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
    }

    bool Boot(const FActorTestScript* Script = nullptr, bool bExternalEntities = false, bool bPresentation = false,
        bool bDeterministic = false)
    {
        FLuauFlowWorldConfig Config;
        Config.StepDriverMode = ELuauFlowStepDriver::ExternalLogicFrame;
        Config.bEnableNativeCodegen = false;
        Config.ScriptWatchdogMs = 0;
        Config.bEnableCoreRealtime = !bDeterministic;
        Config.bEnableCorePresentation = bPresentation;
        if (bExternalEntities)
        {
            Config.EntitySpawnPolicy = ELuauFlowEntitySpawnPolicy::ExternalCommandOnly;
            Config.CompletionAuthority = ELuauFlowCompletionAuthority::ProjectSimulation;
        }
        if (bDeterministic)
        {
            Config.bDeterministicExecution = true;
            Config.FixedDtMs = 16;
            Flow->OnConfigureRuntimeDelegate.AddLambda([](FLuauFlowRuntimeBootContext& Context)
            {
                // Only the engine-independent framework and this fixture's script root are involved.
                Context.SetDeterministicSourceValidator([](void*, const char* Path, const char*, std::size_t)
                {
                    const std::string_view Module(Path);
                    return Module.starts_with("@luauflow/") || Module.starts_with("@luauflow-gen/") ||
                        Module.starts_with("@actor-test/");
                }, nullptr);
            });
        }
        if (Script)
        {
            Config.EntryModule = Script->Entry;
            Config.ScriptRoots.Add(TEXT("actor-test"), Script->Directory);
        }
        return Flow->RegisterStepDriverProvider(Driver) && Flow->BootWithConfig(Config);
    }

    template <typename T = ULuauFlowComponent>
    T* SpawnComponent(const FVector& Location = FVector::ZeroVector)
    {
        AActor* Actor = World->SpawnActor<AActor>();
        USceneComponent* Root = NewObject<USceneComponent>(Actor);
        Actor->SetRootComponent(Root);
        Root->RegisterComponent();
        Actor->SetActorLocation(Location);
        T* Component = NewObject<T>(Actor);
        Component->RegisterComponent();
        return Component;
    }

    static void StartComponent(ULuauFlowComponent& Component, const TCHAR* ScriptModule = MovementModule)
    {
        Component.ScriptModule = ScriptModule;
        Component.GetOwner()->DispatchBeginPlay();
    }

    FActorTestDriver Driver;
    UWorld* World = nullptr;
    ULuauFlowSubsystem* Flow = nullptr;
    ULuauFlowActorSubsystem* Actors = nullptr;
};

class FTestExecutor final : public ILuauFlowActorIntentExecutor
{
public:
    explicit FTestExecutor(ULuauFlowSubsystem& InFlow) : Flow(InFlow) {}

    bool SupportsIntent(uint16 MessageId) const override
    {
        return MessageId == Realtime::Id::StopMove || (MessageId == Realtime::Id::MoveTo && bSupportsMove);
    }

    bool ExecuteIntent(FLuauFlowHandle Handle, ULuauFlowComponent* Component, const lf::MessageView& Msg,
        const FLuauFlowActionTicket* Ticket) override
    {
        bLastMoveHadVisual = Component != nullptr;
        if (Msg.MessageId == Realtime::Id::MoveTo && Ticket)
        {
            const auto Move = Msg.ReadAs<Realtime::MoveTo>();
            if (!Move)
            {
                return false;
            }
            Tickets.Add(*Ticket);
            SpeedMode = Move->SpeedMode;
            Goal = FVector(Move->Goal.X, Move->Goal.Y, Move->Goal.Z);
            if (bRebindDuringMove)
            {
                FLuauFlowHandle NewHandle;
                uint16 NewEpoch = 0;
                bool bIssued = false;
                Flow.Rebind(Handle, ELuauFlowHostType::Mass, 0, Core::MigrationHandoffPolicy::ContinueExisting,
                    NewHandle, NewEpoch, ReplacementTicket, bIssued);
            }
            return bAcceptMove;
        }
        if (Msg.MessageId == Realtime::Id::StopMove && !Ticket && !Tickets.IsEmpty())
        {
            ++Stops;
            StopResult = Flow.SubmitActionDone(Tickets.Last(), Core::ActionResult::Cancelled);
            return true;
        }
        return false;
    }

    void CancelAction(FLuauFlowHandle, ULuauFlowComponent*, uint32 Token) override
    {
        LastCancel = Token;
    }

    void OnEntityUnbinding(FLuauFlowHandle Handle, ULuauFlowComponent* Component) override
    {
        ++Unbindings;
        if (DuringUnbinding)
        {
            DuringUnbinding();
        }
        if (bAttemptRecursiveDestroy)
        {
            bAttemptRecursiveDestroy = false;
            bRecursiveDestroySucceeded = Flow.DestroyEntity(Handle, 0);
        }
        bUnboundBeforeDestroy = LuauFlow::ResolveHandle(Flow, Handle.GetEntityId()).Handle.Raw == Handle.Raw;
        bUnboundWithVisual = Component != nullptr;
    }

    void HandleRequestDespawn(FLuauFlowHandle, ULuauFlowComponent*, uint8 Reason) override
    {
        Requests.Add(Reason);
    }

    ULuauFlowSubsystem& Flow;
    TArray<FLuauFlowActionTicket> Tickets;
    FLuauFlowActionTicket ReplacementTicket;
    TArray<uint8> Requests;
    FVector Goal = FVector::ZeroVector;
    uint32 LastCancel = 0;
    uint8 SpeedMode = 0;
    int32 Stops = 0;
    int32 Unbindings = 0;
    TFunction<void()> DuringUnbinding;
    bool bAttemptRecursiveDestroy = false;
    bool bRecursiveDestroySucceeded = false;
    lf::BufferStatus StopResult = lf::BufferStatus::Busy;
    bool bSupportsMove = true;
    bool bAcceptMove = true;
    bool bRebindDuringMove = false;
    bool bLastMoveHadVisual = false;
    bool bUnboundBeforeDestroy = false;
    bool bUnboundWithVisual = false;
};

class FTestQueryProvider final : public ILuauFlowActorQueryProvider
{
public:
    explicit FTestQueryProvider(FLuauFlowQueryFnMeta InFunction) : Function(InFunction) {}

    const FLuauFlowQueryFnMeta* GetFunctions(std::size_t& Count) const override
    {
        ++Reads;
        Count = 1;
        return &Function;
    }

    FLuauFlowQueryFnMeta Function;
    mutable int32 Reads = 0;
};

constexpr uint8 Report(Core::ActionResult Result)
{
    return static_cast<uint8>(10 + static_cast<uint8>(Result));
}

bool ReceiveRepNotify(ULuauFlowComponent& Component, FName PropertyName)
{
    const FProperty* Property = FindFProperty<FProperty>(ULuauFlowComponent::StaticClass(), PropertyName);
    UFunction* Notify = Property ? Component.FindFunction(Property->RepNotifyFunc) : nullptr;
    if (!Notify)
    {
        return false;
    }
    Component.ProcessEvent(Notify, nullptr);
    return true;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorInstanceIsolation, "LuauFlow.Actor.InstanceIsolation", ActorTestFlags)

bool FLuauFlowActorInstanceIsolation::RunTest(const FString&)
{
    FActorTestDriver Secondary;
    const FActorTestScript Script(MovementScript);
    FActorTestWorld World;
    if (!TestTrue(TEXT("Boot default instance"), Script.bSaved && World.Boot(&Script))) return false;
    // Miss a creation notification, then run the production subscription and replay path.
    World.Flow->OnInstanceAdded.RemoveAll(World.Actors);
    World.Flow->OnInstanceRemoving.RemoveAll(World.Actors);
    auto* Other = World.Flow->CreateRuntime(5);
    // Optional adapters such as ActorGAS can call EnsureInstance on our behalf.
    // Delay this notification for every subscriber to model a genuinely late host.
    FOnLuauFlowInstance SavedSubscribers;
    Swap(SavedSubscribers, World.Flow->OnInstanceAdded);
    auto* Running = World.Flow->CreateRuntime(9);
    Swap(SavedSubscribers, World.Flow->OnInstanceAdded);
    FLuauFlowWorldConfig Initial;
    Initial.StepDriverMode = ELuauFlowStepDriver::DefaultWorldTick;
    Initial.EntitySpawnPolicy = ELuauFlowEntitySpawnPolicy::ExternalCommandOnly;
    Initial.CompletionAuthority = ELuauFlowCompletionAuthority::ProjectSimulation;
    if (!TestTrue(TEXT("Boot before Actor subscription"), Running && Running->BootWithConfig(Initial))) return false;
    World.Actors->ObserveRuntimes();
    World.Flow->OnInstanceAdded.Broadcast(*Running);
    auto* Missed = ULuauFlowActorSubsystem::Find(World.World, 9);
    if (!TestTrue(TEXT("Actor creation requires Boot callbacks"), Missed &&
        !Missed->CreateLogicalEntity(MovementModule, 0).IsValid())) return false;
    if (!TestTrue(TEXT("Restart with Actor adapter"), Running->ResetRuntime() && Running->BootWithConfig(Initial))) return false;
    const auto Created = Missed->CreateLogicalEntity(MovementModule, 0);
    if (!TestTrue(TEXT("Actor accepts entities after restart"), Created.IsValid() &&
        Missed->DestroyLogicalEntity(Created, 0) && World.Flow->DestroyRuntime(9))) return false;
    if (!TestNotNull(TEXT("Create secondary"), Other)) return false;
    auto* Late = ULuauFlowActorSubsystem::Find(World.World, 5);
    if (!TestNotNull(TEXT("Late Actor adapter"), Late)) return false;
    World.Flow->OnInstanceAdded.Broadcast(*Other);
    TestTrue(TEXT("Repeated notification is idempotent"), Late == ULuauFlowActorSubsystem::Find(World.World, 5));
    FLuauFlowWorldConfig Config = World.Flow->GetWorldConfig();
    if (!TestTrue(TEXT("Boot secondary"), Other->RegisterStepDriverProvider(Secondary) && Other->BootWithConfig(Config))) return false;
    const auto FirstExecutor = MakeShared<FTestExecutor>(*World.Flow);
    const auto SecondExecutor = MakeShared<FTestExecutor>(*Other);
    auto* First = World.SpawnComponent();
    auto* Second = World.SpawnComponent();
    Second->RuntimeKey = 5;
    First->BindIntentExecutor(FirstExecutor);
    Second->BindIntentExecutor(SecondExecutor);
    World.StartComponent(*First);
    World.StartComponent(*Second);
    TestTrue(TEXT("Instance-local IDs may collide"), First->GetHandle().IsValid() && First->GetHandle() == Second->GetHandle());
    if (!TestTrue(TEXT("Both clocks advance"), World.Driver.Step() && Secondary.Step()) ||
        !TestTrue(TEXT("One task per world"), FirstExecutor->Tickets.Num() == 1 && SecondExecutor->Tickets.Num() == 1)) return false;
    TestTrue(TEXT("Scoped tickets"), FirstExecutor->Tickets[0].GetRuntimeId() != SecondExecutor->Tickets[0].GetRuntimeId());
    auto* Unbound = NewObject<ULuauFlowComponent>(Second->GetOwner());
    Unbound->RuntimeKey = 0;
    Second->GetOwner()->AddInstanceComponent(Unbound);
    ULuauFlowComponent* Selected = nullptr;
    TestTrue(TEXT("Live binding wins over differently configured siblings"),
        ULuauFlowComponent::ResolveOwnerBinding(Second->GetOwner(), Selected) && Selected == Second);
    const auto OldTicket = SecondExecutor->Tickets[0];
    bool bObservedRemoval = false;
    const auto OnRemoving = World.Flow->OnInstanceRemoving.AddLambda([&](ULuauFlowSubsystem& Removed)
    {
        bObservedRemoval = true;
        TestNull(TEXT("Teardown cannot recreate an adapter"), World.Actors->EnsureInstance(Removed));
    });
    TestTrue(TEXT("Destroy only secondary"), World.Flow->DestroyRuntime(5));
    World.Flow->OnInstanceRemoving.Remove(OnRemoving);
    TestTrue(TEXT("Observed removal"), bObservedRemoval);
    TestTrue(TEXT("Only default remains bound"), First->GetHandle().IsValid() && !Second->GetHandle().IsValid());
    TestNull(TEXT("Unknown host has no fallback"), ULuauFlowActorSubsystem::Find(World.World, 5));
    auto* Replacement = World.Flow->CreateRuntime(5);
    if (!TestTrue(TEXT("Reboot same key"), Replacement && Replacement->RegisterStepDriverProvider(Secondary) &&
        Replacement->BootWithConfig(Config))) return false;
    auto* ReplacementActor = ULuauFlowActorSubsystem::Find(World.World, 5);
    TestTrue(TEXT("Replacement adapter owns new runtime"), ReplacementActor && ReplacementActor->FlowSubsystem == Replacement);
    TestTrue(TEXT("Reject old receipt after recreation"),
        Replacement->SubmitActionDone(OldTicket, lf::gen::Core::ActionResult::Succeeded) == lf::BufferStatus::InvalidTicket);
    TestTrue(TEXT("Remove replacement"), World.Flow->DestroyRuntime(5));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorExecutorRouting, "LuauFlow.Actor.ExecutorRoutingAndFailFast", ActorTestFlags)

bool FLuauFlowActorExecutorRouting::RunTest(const FString&)
{
    const FActorTestScript Script(MovementScript);
    FActorTestWorld World;
    double Offset = 5;
    {
        char Name[] = "actorTestExtension";
        char Signature[] = "(value: number) -> (number, string)";
        FTestQueryProvider Query({Name, Signature,
            [](lua_State* State, const FLuauFlowQueryContext& Context, void* UserData)
            {
                double Value = 0;
                if (Context.GetArgCount(State) != 1 || !Context.GetNumber(State, 1, Value))
                {
                    return 0;
                }
                Context.PushNumber(State, Value + *static_cast<const double*>(UserData));
                Context.PushString(State, std::string_view("query\0result", 12));
                return 2;
            }, &Offset, true});
        if (!TestTrue(TEXT("Install script and register stack-owned extension queries"),
                Script.bSaved && World.Actors->RegisterQueryProvider(&Query)) ||
            !TestEqual(TEXT("Read query metadata during registration"), Query.Reads, 1))
        {
            return false;
        }
        Name[0] = 'x';
        Signature[0] = '!';
        Query.Function = {};
    }
    if (!TestTrue(TEXT("Boot runtime after the provider and its metadata leave scope"), World.Boot(&Script)))
    {
        return false;
    }

    const auto Character = MakeShared<FTestExecutor>(*World.Flow);
    const auto Vehicle = MakeShared<FTestExecutor>(*World.Flow);
    const auto Unsupported = MakeShared<FTestExecutor>(*World.Flow);
    const auto QueueFull = MakeShared<FTestExecutor>(*World.Flow);
    Unsupported->bSupportsMove = false;
    QueueFull->bAcceptMove = false;
    int32 FactoriesCalled = 0;
    TestTrue(TEXT("Register executor factory"), World.Actors->RegisterExecutorFactory(TEXT("Character"),
        FLuauFlowActorExecutorFactory::CreateLambda([Character, &FactoriesCalled](ULuauFlowComponent&)
            -> TSharedPtr<ILuauFlowActorIntentExecutor>
        {
            ++FactoriesCalled;
            return Character;
        })));
    ULuauFlowComponent* CharacterComponent = World.SpawnComponent(FVector(7, 8, 9));
    CharacterComponent->ExecutorId = TEXT("Character");
    CharacterComponent->DefaultSpawnFlags = 2;
    FActorTestWorld::StartComponent(*CharacterComponent);
    for (const TSharedPtr<FTestExecutor>& Executor : {Vehicle, Unsupported, QueueFull})
    {
        ULuauFlowComponent* Component = World.SpawnComponent();
        Component->BindIntentExecutor(Executor);
        FActorTestWorld::StartComponent(*Component);
    }

    if (!TestTrue(TEXT("Script emits first MoveTo for every entity"), World.Driver.Step()) ||
        !TestEqual(TEXT("Character routed to factory executor"), Character->Tickets.Num(), 1) ||
        !TestEqual(TEXT("Vehicle routed to explicit executor"), Vehicle->Tickets.Num(), 1))
    {
        return false;
    }
    TestEqual(TEXT("Factory resolved once per binding"), FactoriesCalled, 1);
    TestEqual(TEXT("Character movement goal"), Character->Goal, FVector(10, 20, 30));
    TestEqual(TEXT("Vehicle receives speed mode untouched"), Vehicle->SpeedMode, uint8{3});
    TestEqual(TEXT("Unsupported capability prevented ExecuteIntent"), Unsupported->Tickets.Num(), 0);
    TestEqual(TEXT("Queue failure reported to the supported executor"), QueueFull->Tickets.Num(), 1);

    CharacterComponent->PostSignal(TEXT("ActorTestStop"));
    TestEqual(TEXT("Vehicle accepts completion"), World.Flow->SubmitActionDone(Vehicle->Tickets[0],
        Core::ActionResult::Succeeded), lf::BufferStatus::Ok);
    TestTrue(TEXT("Next frame delivers failures and StopMove"), World.Driver.Step());
    TestEqual(TEXT("Unsupported script receives one failure"), Unsupported->Requests, TArray<uint8>{Report(Core::ActionResult::Failed)});
    TestEqual(TEXT("Queue-full script receives one failure"), QueueFull->Requests, TArray<uint8>{Report(Core::ActionResult::Failed)});
    TestEqual(TEXT("Vehicle script receives success"), Vehicle->Requests, TArray<uint8>{Report(Core::ActionResult::Succeeded)});
    TestEqual(TEXT("StopMove dispatched once"), Character->Stops, 1);
    TestEqual(TEXT("StopMove submits Cancelled with original ticket"), Character->StopResult, lf::BufferStatus::Ok);
    TestTrue(TEXT("Deliver cancellation"), World.Driver.Step());
    TestEqual(TEXT("Character script receives cancellation"), Character->Requests, TArray<uint8>{Report(Core::ActionResult::Cancelled)});
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorRejectedIntent, "LuauFlow.Actor.RejectedIntentCompletion", ActorTestFlags)

bool FLuauFlowActorRejectedIntent::RunTest(const FString&)
{
    const FActorTestScript Script(TEXT(R"lua(
local boot = require("@luauflow/boot")
local Core = require("@luauflow-gen/Core.buffer.gen")
local LF = require("@luauflow/core")
local Actions = require("@luauflow/actions")
local HFSM = require("@luauflow/hfsm")
local Step = require("@luauflow/step")
local Wire = require("@luauflow/wire")
local resultByEpoch, doneByEpoch = {}, {}
local payload = {}

HFSM.register(LF.name("@actor-test/Movement"), HFSM.define({
    name = "RejectedMove", initial = "Active", stateNames = {"Active"}, states = { Active = {
        run = function(ctx)
            local result = Actions.moveTo(ctx, vector.create(10, 20, 30), 1, 3)
            assert(resultByEpoch[ctx.hostEpoch] == nil)
            resultByEpoch[ctx.hostEpoch] = result
        end,
    } },
}))

return {schemaHashes = boot.schemaHashes, stepLoop = function()
    local inbound, outbound, dt, frame = coroutine.yield()
    while true do
        local count, stop = Wire.readFrame(inbound, 0)
        local cursor = Wire.FrameSize
        for _ = 1, count do
            local id, size, _, _, offset = Wire.readMessage(inbound, cursor, stop)
            if id == Core.Id.ActionDone then
                assert(frame == 2 and Core.read_ActionDone(inbound, offset, size, payload))
                assert(payload.Result == Core.ActionResult.Failed and not doneByEpoch[payload.HostEpoch])
                doneByEpoch[payload.HostEpoch] = true
            end
            cursor = offset + size
        end
        local bytes, messages = Step.stepOnce(inbound, outbound, dt, frame)
        if frame == 2 then
            assert(doneByEpoch[1] and doneByEpoch[2])
            assert(resultByEpoch[1] == Core.ActionResult.Failed and resultByEpoch[2] == Core.ActionResult.Failed)
        end
        inbound, outbound, dt, frame = coroutine.yield(bytes, messages)
    end
end}
)lua"));

    for (const bool bExternalEntities : {false, true})
    {
        FActorTestWorld World;
        if (!TestTrue(TEXT("Boot runtime"), Script.bSaved && World.Boot(&Script, bExternalEntities)))
        {
            return false;
        }
        const FLuauFlowHandle Unbound = World.Flow->CreateEntity(ELuauFlowHostType::Actor,
            World.Flow->InternName(MovementModule), 0, 0);
        TestTrue(TEXT("Core creates a valid Actor handle without an Actor record"), Unbound.IsValid());
        TestNull(TEXT("Unbound entity has no visual binding"), World.Actors->ResolveComponentByEntityId(Unbound.GetEntityId()));

        const auto Migrating = MakeShared<FTestExecutor>(*World.Flow);
        Migrating->bRebindDuringMove = true;
        Migrating->bAcceptMove = false;
        FLuauFlowHandle Original;
        if (bExternalEntities)
        {
            Original = World.Actors->CreateLogicalEntity(MovementModule, 0, Migrating);
        }
        else
        {
            ULuauFlowComponent* Component = World.SpawnComponent();
            Component->BindIntentExecutor(Migrating);
            FActorTestWorld::StartComponent(*Component);
            Original = Component->GetHandle();
        }
        if (!TestTrue(TEXT("Create the entity that migrates during ExecuteIntent"), Original.IsValid()) ||
            !TestTrue(TEXT("Dispatch both rejected moves"), World.Driver.Step()))
        {
            return false;
        }
        TestEqual(TEXT("Migrating executor receives one move"), Migrating->Tickets.Num(), 1);
        TestEqual(TEXT("ContinueExisting issues a ticket with the replacement host"),
            Migrating->ReplacementTicket.GetHandle().GetHostType(), ELuauFlowHostType::Mass);
        TestEqual(TEXT("ContinueExisting issues the replacement epoch"), Migrating->ReplacementTicket.GetStartEpoch(), uint16{2});
        TestTrue(TEXT("Each Luau waiter receives exactly one Failed with its current epoch"), World.Driver.Step());
        TestTrue(TEXT("No duplicate ActionDone on a later frame"), World.Driver.Step());
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorPausedDespawn, "LuauFlow.Actor.DestroyWhileDebugPaused", ActorTestFlags)

bool FLuauFlowActorPausedDespawn::RunTest(const FString&)
{
    const FActorTestScript Script(MovementScript);
    bool bPauseOnce = true;
    FActorTestWorld World;
    {
        FTestQueryProvider Query({"actorTestPause", "() -> ()",
            [](lua_State* State, const FLuauFlowQueryContext& Context, void* UserData)
            {
                bool& bShouldPause = *static_cast<bool*>(UserData);
                if (!bShouldPause)
                {
                    return 0;
                }
                bShouldPause = false;
                return Context.BreakDebugStepForTest(State);
            }, &bPauseOnce, false});
        if (!TestTrue(TEXT("Register the debugger test query"), World.Actors->RegisterQueryProvider(&Query)))
        {
            return false;
        }
    }
    if (!TestTrue(TEXT("Boot runtime"), Script.bSaved && World.Boot(&Script)))
    {
        return false;
    }
    const auto Executor = MakeShared<FTestExecutor>(*World.Flow);
    ULuauFlowComponent* Component = World.SpawnComponent();
    Component->DefaultSpawnFlags = 1;
    Component->BindIntentExecutor(Executor);
    FActorTestWorld::StartComponent(*Component);
    const FLuauFlowHandle Handle = Component->GetHandle();
    if (!TestTrue(TEXT("Pause after Luau writes intents"), World.Driver.Step()) ||
        !TestEqual(TEXT("Frame is debug paused before dispatch"), World.Flow->GetVMState(), ELuauFlowVMState::DebugPaused))
    {
        return false;
    }

    Executor->DuringUnbinding = [&]()
    {
        TestFalse(TEXT("Unbinding cannot resume a debug step"), World.Flow->ResumeDebugStep());
    };
    TestTrue(TEXT("Destroy the Actor while paused"), Component->GetOwner()->Destroy());
    TestEqual(TEXT("Executor unbinds synchronously once"), Executor->Unbindings, 1);
    TestTrue(TEXT("Unbinding sees the visual and the still-live native handle"),
        Executor->bUnboundWithVisual && Executor->bUnboundBeforeDestroy);
    TestFalse(TEXT("Paused destruction clears the visual binding"), Component->GetHandle().IsValid());
    TestTrue(TEXT("Native destruction waits for resume"),
        LuauFlow::ResolveHandle(*World.Flow, Handle.GetEntityId()).Handle.Raw == Handle.Raw);

    TestTrue(TEXT("Resume the sealed frame"), World.Flow->ResumeDebugStep());
    TestFalse(TEXT("Resume flushes native destruction"),
        LuauFlow::ResolveHandle(*World.Flow, Handle.GetEntityId()).Handle.Raw == Handle.Raw);
    TestTrue(TEXT("Buffered intents never reach the unbound executor"), Executor->Requests.IsEmpty() && Executor->Tickets.IsEmpty());

    const auto Observer = MakeShared<FTestExecutor>(*World.Flow);
    ULuauFlowComponent* ObserverComponent = World.SpawnComponent();
    ObserverComponent->DefaultSpawnFlags = 4;
    ObserverComponent->BindIntentExecutor(Observer);
    FActorTestWorld::StartComponent(*ObserverComponent);
    TestTrue(TEXT("Deliver the deferred EntityDespawned notification"), World.Driver.Step());
    TestEqual(TEXT("Luau observes exactly one despawn"), Observer->Requests, TArray<uint8>{31});
    TestEqual(TEXT("Resume did not unbind the executor again"), Executor->Unbindings, 1);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorPausedGuard, "LuauFlow.Actor.PausedDestroyGuard", ActorTestFlags)

bool FLuauFlowActorPausedGuard::RunTest(const FString&)
{
    const FActorTestScript Script(MovementScript);
    bool bPauseOnce = true;
    bool bAllow = false;
    TFunction<void(FLuauFlowHandle)> OnGuard;
    FActorTestWorld World;
    World.Flow->OnConfigureRuntimeDelegate.AddLambda([&bAllow, &OnGuard](FLuauFlowRuntimeBootContext& Context)
    {
        Context.RegisterBeforeDestroyEntity(ELuauFlowHostType::Actor,
            FOnLuauFlowBeforeDestroyEntity::CreateLambda([&bAllow, &OnGuard](FLuauFlowHandle Entity)
            {
                if (OnGuard) { OnGuard(Entity); }
                return bAllow;
            }));
    });
    {
        FTestQueryProvider Query({"actorTestPause", "() -> ()",
            [](lua_State* State, const FLuauFlowQueryContext& Context, void* UserData)
            {
                bool& bShouldPause = *static_cast<bool*>(UserData);
                if (!bShouldPause)
                {
                    return 0;
                }
                bShouldPause = false;
                return Context.BreakDebugStepForTest(State);
            }, &bPauseOnce, false});
        if (!TestTrue(TEXT("Register the debugger test query"), World.Actors->RegisterQueryProvider(&Query)))
        {
            return false;
        }
    }
    if (!TestTrue(TEXT("Boot runtime"), Script.bSaved && World.Boot(&Script)))
    {
        return false;
    }
    const auto Executor = MakeShared<FTestExecutor>(*World.Flow);
    ULuauFlowComponent* Component = World.SpawnComponent();
    Component->DefaultSpawnFlags = 1;
    Component->BindIntentExecutor(Executor);
    FActorTestWorld::StartComponent(*Component);
    const FLuauFlowHandle Handle = Component->GetHandle();
    ULuauFlowComponent* Second = World.SpawnComponent();
    Second->BindIntentExecutor(MakeShared<FTestExecutor>(*World.Flow));
    FActorTestWorld::StartComponent(*Second);
    const auto SecondHandle = Second->GetHandle();
    if (!TestTrue(TEXT("Pause after Luau writes intents"), World.Driver.Step()) ||
        !TestEqual(TEXT("Frame is debug paused before dispatch"), World.Flow->GetVMState(), ELuauFlowVMState::DebugPaused))
    {
        return false;
    }

    TestTrue(TEXT("Queue guarded destruction"), World.Actors->DestroyLogicalEntity(Handle, 1));
    TestFalse(TEXT("Duplicate request refused"), World.Actors->DestroyLogicalEntity(Handle, 1));
    TestTrue(TEXT("No premature cleanup"), Component->GetHandle() == Handle && Executor->Unbindings == 0);
    TestTrue(TEXT("Queue another actor via runtime"), World.Flow->DestroyEntity(SecondHandle, 1));
    int32 Attempts = 0;
    auto TryMigrateSecond = [&]()
    {
        ++Attempts;
        FLuauFlowHandle NewHandle;
        FLuauFlowActionTicket Ticket;
        uint16 Epoch = 0;
        bool bIssued = false;
        TestFalse(TEXT("No migration while pending"), World.Flow->Rebind(SecondHandle, ELuauFlowHostType::Mass,
            0, Core::MigrationHandoffPolicy::Cancel, NewHandle, Epoch, Ticket, bIssued));
        TestFalse(TEXT("No duplicate while pending"), World.Flow->DestroyEntity(SecondHandle, 1));
    };
    OnGuard = [&](FLuauFlowHandle Entity) { if (Entity == Handle) { TryMigrateSecond(); } };
    const auto Hook = World.Flow->OnOutboundReadyDelegate.AddLambda(
        [&](const uint8*, uint32, uint32, uint32) { TryMigrateSecond(); });
    TestTrue(TEXT("Resume and run guard"), World.Flow->ResumeDebugStep());
    World.Flow->OnOutboundReadyDelegate.Remove(Hook);
    OnGuard = nullptr;
    TestEqual(TEXT("Both dispatch and the first guard tried migration"), Attempts, 2);
    TestTrue(TEXT("Veto releases the pending marker"), Second->GetHandle() == SecondHandle &&
        !World.Flow->IsDestroyPending(SecondHandle.GetEntityId()));
    TestTrue(TEXT("Veto preserves binding"), Component->GetHandle() == Handle && Executor->Unbindings == 0);
    bAllow = true;
    TestTrue(TEXT("Retry allowed"), World.Flow->DestroyEntity(Handle, 1));
    TestEqual(TEXT("Cleanup once"), Executor->Unbindings, 1);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorDestroyEntrypoints, "LuauFlow.Actor.DestroyEntrypoints", ActorTestFlags)

bool FLuauFlowActorDestroyEntrypoints::RunTest(const FString&)
{
    const FActorTestScript Script(MovementScript);
    bool bAllow = false;
    FActorTestWorld World;
    World.Flow->OnConfigureRuntimeDelegate.AddLambda([&bAllow](FLuauFlowRuntimeBootContext& Context)
    {
        Context.RegisterBeforeDestroyEntity(ELuauFlowHostType::Actor,
            FOnLuauFlowBeforeDestroyEntity::CreateLambda([&bAllow](FLuauFlowHandle) { return bAllow; }));
    });
    if (!TestTrue(TEXT("Boot runtime"), Script.bSaved && World.Boot(&Script)))
    {
        return false;
    }
    ULuauFlowComponent* Component = World.SpawnComponent();
    const auto Executor = MakeShared<FTestExecutor>(*World.Flow);
    Component->BindIntentExecutor(Executor);
    FActorTestWorld::StartComponent(*Component);
    const FLuauFlowHandle Old = Component->GetHandle();
    TestFalse(TEXT("Project guard can veto destruction"), World.Flow->DestroyEntity(Old, 0));
    TestTrue(TEXT("Veto leaves binding intact"), Component->GetHandle() == Old && Executor->Unbindings == 0);
    bAllow = true;
    Executor->DuringUnbinding = [&]()
    {
        TestFalse(TEXT("Unbinding cannot drive another frame"), World.Driver.Step());
    };
    Executor->bAttemptRecursiveDestroy = true;
    TestTrue(TEXT("Runtime accepts direct destroy"), World.Flow->DestroyEntity(Old, 0));
    TestFalse(TEXT("Recursive destroy rejected"), Executor->bRecursiveDestroySucceeded);
    TestTrue(TEXT("Executor sees live handle and visual"), Executor->bUnboundBeforeDestroy && Executor->bUnboundWithVisual);
    TestFalse(TEXT("Component unbound"), Component->GetHandle().IsValid());
    TestFalse(TEXT("Duplicate destroy rejected"), World.Flow->DestroyEntity(Old, 0));
    TestEqual(TEXT("One cleanup"), Executor->Unbindings, 1);
    Component->BindIntentExecutor(Executor);
    const FLuauFlowHandle Next = Component->RebindToNewEntity();
    TestTrue(TEXT("Reused component gets a fresh identity"), Next.IsValid() && Next != Old);
    TestTrue(TEXT("Actor entrypoint also destroys"), World.Actors->DestroyLogicalEntity(Next, 0));
    TestEqual(TEXT("One cleanup per lifetime"), Executor->Unbindings, 2);
    TestFalse(TEXT("No stale component handle"), Component->GetHandle().IsValid());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorExpiredGuard, "LuauFlow.Actor.ExpiredDestroyGuard", ActorTestFlags)

bool FLuauFlowActorExpiredGuard::RunTest(const FString&)
{
    const FActorTestScript Script(MovementScript);
    FActorTestWorld World;
    UObject* Owner = NewObject<ULuauFlowActorTestComponent>();
    World.Flow->OnConfigureRuntimeDelegate.AddLambda([Owner](FLuauFlowRuntimeBootContext& Context)
    {
        Context.RegisterBeforeDestroyEntity(ELuauFlowHostType::Actor,
            FOnLuauFlowBeforeDestroyEntity::CreateWeakLambda(Owner, [](FLuauFlowHandle) { return false; }));
    });
    if (!TestTrue(TEXT("Boot runtime"), Script.bSaved && World.Boot(&Script)))
    {
        return false;
    }
    ULuauFlowComponent* Component = World.SpawnComponent();
    const auto Executor = MakeShared<FTestExecutor>(*World.Flow);
    Component->BindIntentExecutor(Executor);
    FActorTestWorld::StartComponent(*Component);
    const auto Handle = Component->GetHandle();
    TestFalse(TEXT("Live guard vetoes"), World.Flow->DestroyEntity(Handle, 0));
    Owner->MarkAsGarbage();
    TestTrue(TEXT("Expired project guard no longer vetoes"), World.Flow->DestroyEntity(Handle, 0));
    TestEqual(TEXT("Host cleanup still runs once"), Executor->Unbindings, 1);
    TestFalse(TEXT("No stale visual"), Component->GetHandle().IsValid());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorUnavailable, "LuauFlow.Actor.RuntimeUnavailable", ActorTestFlags)

bool FLuauFlowActorUnavailable::RunTest(const FString&)
{
    const FActorTestScript Script(MovementScript);
    for (const bool bFault : {false, true})
    {
        FActorTestWorld World;
        if (!TestTrue(TEXT("Boot runtime"), Script.bSaved && World.Boot(&Script)))
        {
            return false;
        }
        const auto Config = World.Flow->GetWorldConfig();
        ULuauFlowComponent* Component = World.SpawnComponent();
        const auto Executor = MakeShared<FTestExecutor>(*World.Flow);
        Component->BindIntentExecutor(Executor);
        FActorTestWorld::StartComponent(*Component);
        if (!TestTrue(TEXT("Start one host action"), World.Driver.Step() && Executor->Tickets.Num() == 1))
        {
            return false;
        }
        const auto Old = Executor->Tickets[0];
        if (bFault)
        {
            AddExpectedErrorPlain(TEXT("Actor test forced fault"), EAutomationExpectedErrorFlags::Contains);
            World.Flow->FaultRuntime(TEXT("Actor test forced fault"));
            TestEqual(TEXT("Fault immediately unbinds"), Executor->Unbindings, 1);
            TestFalse(TEXT("Fault immediately clears visual"), Component->GetHandle().IsValid());
        }
        TestTrue(TEXT("Reset runtime"), World.Flow->ResetRuntime());
        TestFalse(TEXT("No stale visual"), Component->GetHandle().IsValid());
        TestTrue(TEXT("Restart world"), World.Flow->BootWithConfig(Config));
        TestEqual(TEXT("One cleanup across fault, reset and restart"), Executor->Unbindings, 1);
        TestTrue(TEXT("New runtime refuses old completion"),
            World.Flow->SubmitActionDone(Old, Core::ActionResult::Succeeded) != lf::BufferStatus::Ok);
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorRevokedHandoff, "LuauFlow.Actor.RevokedMigrationTicket", ActorTestFlags)

bool FLuauFlowActorRevokedHandoff::RunTest(const FString&)
{
    const FActorTestScript Script(MovementScript);
    FActorTestWorld World;
    if (!TestTrue(TEXT("Boot runtime"), Script.bSaved && World.Boot(&Script)))
    {
        return false;
    }
    const auto Executor = MakeShared<FTestExecutor>(*World.Flow);
    ULuauFlowComponent* Component = World.SpawnComponent();
    Component->DefaultSpawnFlags = 5;
    Component->BindIntentExecutor(Executor);
    FActorTestWorld::StartComponent(*Component);
    if (!TestTrue(TEXT("Issue a ticket"), World.Driver.Step() && Executor->Tickets.Num() == 1))
    {
        return false;
    }
    const auto Old = Executor->Tickets[0];
    FLuauFlowHandle Intermediate, Final;
    FLuauFlowActionTicket Ticket;
    uint16 Epoch = 0;
    bool bIssued = false;
    if (!TestTrue(TEXT("Cancel on first migration"), World.Flow->Rebind(Old.GetHandle(), ELuauFlowHostType::Mass,
            0, Core::MigrationHandoffPolicy::Cancel, Intermediate, Epoch, Ticket, bIssued)) ||
        !TestFalse(TEXT("No ticket on cancel"), bIssued) ||
        !TestTrue(TEXT("Luau consumes HostMigrated before the return trip"), World.Driver.Step()))
    {
        return false;
    }
    TestTrue(TEXT("Migration back succeeds"), World.Flow->Rebind(Intermediate, ELuauFlowHostType::Actor,
        0, Core::MigrationHandoffPolicy::ContinueExisting, Final, Epoch, Ticket, bIssued));
    TestFalse(TEXT("Never reissue a revoked ticket"), bIssued);
    TestTrue(TEXT("No receipt from the original host"),
        World.Flow->SubmitActionDone(Old, Core::ActionResult::Succeeded) != lf::BufferStatus::Ok);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorPooledTicket, "LuauFlow.Actor.PooledComponentTicketIsolation", ActorTestFlags)

bool FLuauFlowActorPooledTicket::RunTest(const FString&)
{
    const FActorTestScript Script(MovementScript);
    FActorTestWorld World;
    if (!TestTrue(TEXT("Boot runtime"), Script.bSaved && World.Boot(&Script)))
    {
        return false;
    }

    ULuauFlowComponent* Component = World.SpawnComponent();
    const auto A = MakeShared<FTestExecutor>(*World.Flow);
    Component->BindIntentExecutor(A);
    FActorTestWorld::StartComponent(*Component);
    if (!TestTrue(TEXT("A emits MoveTo"), World.Driver.Step()) || !TestEqual(TEXT("A has ticket"), A->Tickets.Num(), 1))
    {
        return false;
    }
    const FLuauFlowActionTicket TicketA = A->Tickets[0];
    Component->ResetForPoolReuse();
    TestFalse(TEXT("Pool reset clears old binding"), Component->GetHandle().IsValid());
    const auto B = MakeShared<FTestExecutor>(*World.Flow);
    Component->BindIntentExecutor(B);
    TestTrue(TEXT("Rebind the same component"), Component->RebindToNewEntity().IsValid());
    if (!TestTrue(TEXT("B emits MoveTo"), World.Driver.Step()) || !TestEqual(TEXT("B has ticket"), B->Tickets.Num(), 1))
    {
        return false;
    }
    const FLuauFlowActionTicket TicketB = B->Tickets[0];
    TestTrue(TEXT("Generation changed"), TicketA.GetHandle() != TicketB.GetHandle());
    TestEqual(TEXT("Same runtime"), TicketA.GetRuntimeId(), TicketB.GetRuntimeId());
    TestEqual(TEXT("A started at epoch one"), TicketA.GetStartEpoch(), uint16{1});
    TestEqual(TEXT("B started at epoch one"), TicketB.GetStartEpoch(), uint16{1});
    TestEqual(TEXT("A issued token one"), TicketA.GetToken(), uint32{1});
    TestEqual(TEXT("B issued token one"), TicketB.GetToken(), uint32{1});
    TestEqual(TEXT("Component rejects A's late callback"), Component->SubmitActionDone(TicketA,
        Core::ActionResult::Succeeded), lf::BufferStatus::InvalidTicket);
    TestTrue(TEXT("Advance while B waits"), World.Driver.Step());
    TestEqual(TEXT("Old callback did not wake B"), B->Requests.Num(), 0);
    TestEqual(TEXT("Component forwards B's ticket"), Component->SubmitActionDone(TicketB,
        Core::ActionResult::Succeeded), lf::BufferStatus::Ok);
    TestTrue(TEXT("Deliver B's own completion"), World.Driver.Step());
    TestEqual(TEXT("B wakes exactly once"), B->Requests, TArray<uint8>{Report(Core::ActionResult::Succeeded)});
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorDespawn, "LuauFlow.Actor.RequestDespawnAndUnbind", ActorTestFlags)

bool FLuauFlowActorDespawn::RunTest(const FString&)
{
    const FActorTestScript Script(MovementScript);
    for (bool bExternal : {false, true})
    {
        FActorTestWorld World;
        if (!TestTrue(TEXT("Boot runtime"), Script.bSaved && World.Boot(&Script, bExternal)))
        {
            return false;
        }
        ULuauFlowComponent* Component = World.SpawnComponent();
        const auto Executor = MakeShared<FTestExecutor>(*World.Flow);
        Component->DefaultSpawnFlags = 1;
        Component->BindIntentExecutor(Executor);
        FActorTestWorld::StartComponent(*Component);
        FLuauFlowHandle Handle = Component->GetHandle();
        if (bExternal)
        {
            TestFalse(TEXT("External BeginPlay leaves shell unbound"), Handle.IsValid());
            Handle = World.Actors->CreateLogicalEntity(MovementModule, 1, Executor);
            TestTrue(TEXT("Attach a visual shell to the externally created entity"), Component->AttachToLogicalEntity(Handle));
        }
        if (!TestTrue(TEXT("Bound logical entity"), Handle.IsValid()) || !TestTrue(TEXT("Dispatch requests and MoveTo"), World.Driver.Step()) ||
            !TestEqual(TEXT("In-flight move captured one ticket"), Executor->Tickets.Num(), 1))
        {
            return false;
        }

        const FLuauFlowActionTicket Ticket = Executor->Tickets[0];
        TestEqual(TEXT("Two requests reach project policy"), Executor->Requests, (TArray<uint8>{2, 2}));
        TestEqual(TEXT("Requests do not unbind"), Executor->Unbindings, 0);
        Component->GetOwner()->Destroy();
        if (bExternal)
        {
            TestEqual(TEXT("Shell destruction preserves the executor"), Executor->Unbindings, 0);
            TestNull(TEXT("Visual shell detached"), World.Actors->ResolveComponentByEntityId(Handle.GetEntityId()));
            TestTrue(TEXT("Logical registration survives shell destruction"),
                LuauFlow::ResolveHandle(*World.Flow, Handle.GetEntityId()).Handle.Raw == Handle.Raw);
            TestEqual(TEXT("Simulation completes action after shell destruction"),
                World.Flow->SubmitActionDone(Ticket, Core::ActionResult::Succeeded), lf::BufferStatus::Ok);
            TestTrue(TEXT("Deliver completion without shell"), World.Driver.Step());
            TestEqual(TEXT("Executor continues receiving requests without a shell"),
                Executor->Requests, (TArray<uint8>{2, 2, Report(Core::ActionResult::Succeeded)}));
            TestTrue(TEXT("Explicit logical destruction"), World.Actors->DestroyLogicalEntity(Handle, 8));
        }
        TestEqual(TEXT("Logical unbind callback once"), Executor->Unbindings, 1);
        TestTrue(TEXT("Callback precedes registry destruction"), Executor->bUnboundBeforeDestroy);
        TestEqual(TEXT("Callback gets a live shell only for lifecycle auto"), Executor->bUnboundWithVisual, !bExternal);
        TestEqual(TEXT("Late action completion rejected"), World.Flow->SubmitActionDone(Ticket,
            Core::ActionResult::Succeeded), lf::BufferStatus::InvalidTicket);

        // A second script reports the count of EntityDespawned notifications consumed in the VM.
        const auto Observer = MakeShared<FTestExecutor>(*World.Flow);
        if (bExternal)
        {
            TestTrue(TEXT("Spawn shell-free observer"), World.Actors->CreateLogicalEntity(MovementModule, 4, Observer).IsValid());
        }
        else
        {
            ULuauFlowComponent* ObserverComponent = World.SpawnComponent();
            ObserverComponent->BindIntentExecutor(Observer);
            ObserverComponent->DefaultSpawnFlags = 4;
            FActorTestWorld::StartComponent(*ObserverComponent);
        }
        TestTrue(TEXT("Process the next lifecycle frame"), World.Driver.Step());
        TestEqual(TEXT("Script consumed exactly one despawn"), Observer->Requests, TArray<uint8>{31});
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorNetSerialize, "LuauFlow.Actor.NetSerializeSize", ActorTestFlags)

bool FLuauFlowActorNetSerialize::RunTest(const FString&)
{
    auto RoundTrip = [this](FLuauFlowSyncedState Source, int64 Bits, uint8 ExpectedCounter)
    {
        FBitWriter Writer(56);
        bool bSuccess = false;
        TestTrue(TEXT("Write packed state"), Source.NetSerialize(Writer, nullptr, bSuccess) && bSuccess);
        TestEqual(TEXT("Packed state size"), Writer.GetNumBits(), Bits);

        FLuauFlowSyncedState Destination;
        Destination.StateFlags = MAX_uint32;
        Destination.Stance = 15;
        Destination.ActionId = Destination.ActionCounter = Destination.Reserved = 255;
        Destination.LookAt.Raw = 17;
        FBitReader Reader(Writer.GetData(), Writer.GetNumBits());
        TestTrue(TEXT("Read packed state"), Destination.NetSerialize(Reader, nullptr, bSuccess) && bSuccess);
        TestEqual(TEXT("Flags round trip and absent high flags cleared"), Destination.StateFlags, Source.StateFlags);
        TestEqual(TEXT("Stance round trip or cleared"), Destination.Stance, Source.Stance);
        TestEqual(TEXT("Action round trip or cleared"), Destination.ActionId, Source.ActionId);
        TestEqual(TEXT("Idle counter omitted and cleared"), Destination.ActionCounter, ExpectedCounter);
        TestEqual(TEXT("Reserved bits cleared"), Destination.Reserved, uint8{0});
        TestTrue(TEXT("LookAt handle removed from packed state"), Destination.LookAt.IsZero());
    };
    FLuauFlowSyncedState State;
    RoundTrip(State, 20, 0);
    State.StateFlags = static_cast<uint32>(Presentation::StateFlags::Moving);
    State.Stance = 3;
    RoundTrip(State, 24, 0);
    State.ActionId = 7;
    State.ActionCounter = 255;
    RoundTrip(State, 40, 255);
    State.StateFlags |= 0x80000000;
    RoundTrip(State, 56, 255);
    State.StateFlags &= 0xFFFF;
    State.ActionId = 0;
    RoundTrip(State, 24, 0);
    return true;
}

#if WITH_EDITOR
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorClientPassive, "LuauFlow.Actor.ClientPassive", ActorTestFlags)

bool FLuauFlowActorClientPassive::RunTest(const FString&)
{
    FLuauFlowWorldConfig& DefaultConfig = GetMutableDefault<ULuauFlowSettings>()->WorldConfig;
    const TGuardValue<FLuauFlowWorldConfig> Restore(DefaultConfig, FLuauFlowWorldConfig{});
    const FActorTestScript Script(MovementScript);
    FActorTestWorld Server(NM_DedicatedServer);
    FActorTestWorld ClientA(NM_Client);
    FActorTestWorld ClientB(NM_Client);
    if (!TestTrue(TEXT("Boot authority runtime in dedicated-server PIE world"), Script.bSaved && Server.Boot(&Script)))
    {
        return false;
    }
    TestEqual(TEXT("Server net mode"), Server.World->GetNetMode(), NM_DedicatedServer);
    ULuauFlowComponent* ServerComponent = Server.SpawnComponent();
    FActorTestWorld::StartComponent(*ServerComponent);
    TestTrue(TEXT("Authority spawned a logical entity"), ServerComponent->GetHandle().IsValid());
    for (FActorTestWorld* Client : {&ClientA, &ClientB})
    {
        TestEqual(TEXT("Client net mode"), Client->World->GetNetMode(), NM_Client);
        TestEqual(TEXT("Passive immediately on initialization"), Client->Flow->GetVMState(), ELuauFlowVMState::Passive);
        ULuauFlowComponent* Component = Client->SpawnComponent();
        FActorTestWorld::StartComponent(*Component);
        TestTrue(TEXT("Local non-replicated client actor can report authority"), Component->GetOwner()->HasAuthority());
        TestFalse(TEXT("Client actor did not create an entity"), Component->GetHandle().IsValid());
        TestNull(TEXT("No client VM or buffers"), Client->Flow->GetRuntime());
    }
    return true;
}
#endif

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorTransientAction, "LuauFlow.Actor.TransientActionRep", ActorTestFlags)

bool FLuauFlowActorTransientAction::RunTest(const FString&)
{
    ULuauFlowActorTestComponent* Component = NewObject<ULuauFlowActorTestComponent>();
    Component->bEnableSyncedStatePresentation = true;
    FLuauFlowSyncedState State;
    State.ActionCounter = 6;
    Component->ApplyReplicatedSyncedState(State);
    TestEqual(TEXT("Idle JIP does not play"), Component->Played.Num(), 0);

    State.ActionId = 1;
    State.ActionCounter = 7;
    State.ActionId = 2;
    State.ActionCounter = 8;
    const FName StateProperty = GET_MEMBER_NAME_CHECKED(ULuauFlowComponent, SyncedState);
    Component->GetClass()->SetUpRuntimeReplicationData();
    const FProperty* SyncedStateProperty = FindFProperty<FProperty>(ULuauFlowComponent::StaticClass(), StateProperty);
    TArray<FLifetimeProperty> Properties;
    Component->GetLifetimeReplicatedProps(Properties);
    TestTrue(TEXT("SyncedState always notifies when received, even with an identical value"),
        SyncedStateProperty && Properties.ContainsByPredicate([SyncedStateProperty](const FLifetimeProperty& Property)
        {
            return Property.RepIndex == SyncedStateProperty->RepIndex &&
                Property.Condition == COND_None && Property.RepNotifyCondition == REPNOTIFY_Always;
        }));
    Component->SyncedState = State;
    TestTrue(TEXT("Notify the first active replicated state"), ReceiveRepNotify(*Component, StateProperty));
    TestTrue(TEXT("Notify the same active state in steady state"), ReceiveRepNotify(*Component, StateProperty));
    TestEqual(TEXT("A and B in one replication interval play only latest B once"), Component->Played, TArray<uint8>{2});
    Component->NotifyBecameIrrelevant();
    TestEqual(TEXT("Leaving relevance stops the montage"), Component->Stops, 1);
    TestTrue(TEXT("Notify the identical active state on relevancy re-entry"), ReceiveRepNotify(*Component, StateProperty));
    TestTrue(TEXT("Notify once more after relevancy re-entry"), ReceiveRepNotify(*Component, StateProperty));
    TestEqual(TEXT("Relevant again with identical baseline plays B"), Component->Played, (TArray<uint8>{2, 2}));

    ULuauFlowActorTestComponent* LateJoiner = NewObject<ULuauFlowActorTestComponent>();
    LateJoiner->bEnableSyncedStatePresentation = true;
    LateJoiner->ApplyReplicatedSyncedState(State);
    TestEqual(TEXT("Active JIP plays B"), LateJoiner->Played, TArray<uint8>{2});

    State.ActionId = 1;
    State.ActionCounter = 255;
    Component->ApplyReplicatedSyncedState(State);
    State.ActionCounter = 0;
    Component->ApplyReplicatedSyncedState(State);
    TestEqual(TEXT("255 to zero replays the same action"), Component->Played, (TArray<uint8>{2, 2, 1, 1}));
    State.ActionCounter = 7;
    Component->ApplyReplicatedSyncedState(State);
    for (int32 Index = 0; Index < 256; ++Index)
    {
        State.ActionCounter = static_cast<uint8>(State.ActionCounter + 1);
        State.ActionId = 2;
    }
    Component->ApplyReplicatedSyncedState(State);
    TestEqual(TEXT("A full counter wrap still plays when the action ID changed"),
        Component->Played, (TArray<uint8>{2, 2, 1, 1, 1, 2}));
    State.ActionId = 0;
    Component->SyncedState = State;
    TestTrue(TEXT("Notify an idle delta"), ReceiveRepNotify(*Component, StateProperty));
    TestTrue(TEXT("Notify the same idle state"), ReceiveRepNotify(*Component, StateProperty));
    TestEqual(TEXT("Idle delta stops the active montage"), Component->Stops, 2);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorPresentationEnable, "LuauFlow.Actor.DynamicPresentationReplication", ActorTestFlags)

bool FLuauFlowActorPresentationEnable::RunTest(const FString&)
{
    ULuauFlowActorTestComponent* Client = NewObject<ULuauFlowActorTestComponent>();
    const FName EnableProperty = GET_MEMBER_NAME_CHECKED(ULuauFlowComponent, bEnableSyncedStatePresentation);
    const FName StateProperty = GET_MEMBER_NAME_CHECKED(ULuauFlowComponent, SyncedState);
    Client->GetClass()->SetUpRuntimeReplicationData();
    const FProperty* Enable = FindFProperty<FProperty>(ULuauFlowComponent::StaticClass(), EnableProperty);
    TArray<FLifetimeProperty> Properties;
    Client->GetLifetimeReplicatedProps(Properties);
    TestTrue(TEXT("The enable flag has a lifetime replication entry"),
        Enable && Properties.ContainsByPredicate([Enable](const FLifetimeProperty& Property)
        {
            return Property.RepIndex == Enable->RepIndex;
        }));

    Client->SyncedState.ActionId = 7;
    Client->SyncedState.ActionCounter = 3;
    TestTrue(TEXT("Receive active state with presentation disabled"), ReceiveRepNotify(*Client, StateProperty));
    TestTrue(TEXT("No action plays before the enable flag arrives"), Client->Played.IsEmpty());
    Client->bEnableSyncedStatePresentation = true;
    TestTrue(TEXT("Receive the enable flag"), ReceiveRepNotify(*Client, EnableProperty));
    TestEqual(TEXT("Enabling applies the received active baseline"), Client->Played, TArray<uint8>{7});
    TestTrue(TEXT("Repeat the active state notify"), ReceiveRepNotify(*Client, StateProperty));
    TestEqual(TEXT("Steady replication does not replay the baseline"), Client->Played, TArray<uint8>{7});
    Client->bEnableSyncedStatePresentation = false;
    TestTrue(TEXT("Receive the disable flag"), ReceiveRepNotify(*Client, EnableProperty));
    TestEqual(TEXT("Disabling stops the current action"), Client->Stops, 1);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorVisualShell, "LuauFlow.Actor.ExternalVisualShellBaseline", ActorTestFlags)

bool FLuauFlowActorVisualShell::RunTest(const FString&)
{
    const FActorTestScript Script(MirrorScript);
    FActorTestWorld World;
    if (!TestTrue(TEXT("Boot with externally managed entities and presentation"), Script.bSaved && World.Boot(&Script, true, true)))
    {
        return false;
    }
    ULuauFlowComponent* Subject = World.SpawnComponent();
    ULuauFlowComponent* FirstTarget = World.SpawnComponent();
    ULuauFlowComponent* SecondTarget = World.SpawnComponent();
    Subject->bEnableSyncedStatePresentation = true;
    const FLuauFlowHandle SubjectHandle = World.Actors->CreateLogicalEntity(MirrorModule, 0);
    const FLuauFlowHandle FirstTargetHandle = World.Actors->CreateLogicalEntity(MirrorModule, 0);
    const FLuauFlowHandle SecondTargetHandle = World.Actors->CreateLogicalEntity(MirrorModule, 0);
    if (!TestTrue(TEXT("Attach all initial shells"), Subject->AttachToLogicalEntity(SubjectHandle) &&
            FirstTarget->AttachToLogicalEntity(FirstTargetHandle) && SecondTarget->AttachToLogicalEntity(SecondTargetHandle)) ||
        !TestTrue(TEXT("Initialize entities"), World.Driver.Step()))
    {
        return false;
    }
    TestEqual(TEXT("Queue state for the first visual shell"), Subject->PostSignal(TEXT("TrackTarget"), 3, FirstTarget->GetOwner()),
        lf::BufferStatus::Ok);
    TestTrue(TEXT("Dispatch initial state"), World.Driver.Step());
    TestEqual(TEXT("Initial shell receives the first baseline"), Subject->SyncedState.ActionId, uint8{3});
    Subject->UnbindEntity();
    TestFalse(TEXT("Old shell is detached"), Subject->GetHandle().IsValid());

    const Core::Signal Signal{World.Flow->InternName(TEXT("TrackTarget")), 7, LuauFlow::FromUE(SecondTargetHandle)};
    TestEqual(TEXT("Queue a newer state for the logical entity without a shell"), World.Flow->WriteInboundRaw(
        Core::Signal::MessageId, SubjectHandle, &Signal, Core::Signal::WireSize), lf::BufferStatus::Ok);
    TestTrue(TEXT("Dispatch the newer state while the shell is absent"), World.Driver.Step());

    SecondTarget->UnbindEntity();
    ULuauFlowComponent* ReplacementTarget = World.SpawnComponent();
    TestTrue(TEXT("Replace the LookAt target shell while the subject is detached"),
        ReplacementTarget->AttachToLogicalEntity(SecondTargetHandle));
    ULuauFlowComponent* Replacement = World.SpawnComponent();
    Replacement->bEnableSyncedStatePresentation = true;
    TestTrue(TEXT("Attach the replacement subject shell"), Replacement->AttachToLogicalEntity(SubjectHandle));
    TestEqual(TEXT("New shell restores the latest stance"), Replacement->SyncedState.Stance, uint8{7});
    TestEqual(TEXT("New shell restores the active action"), Replacement->SyncedState.ActionId, uint8{7});
    TestEqual(TEXT("New shell restores the latest action counter"), Replacement->SyncedState.ActionCounter, uint8{2});
    TestEqual(TEXT("New shell restores the latest flags"), Replacement->SyncedState.StateFlags,
        static_cast<uint32>(Presentation::StateFlags::Moving) | static_cast<uint32>(Presentation::StateFlags::Interacting));
    TestEqual(TEXT("New shell preserves the LookAt entity ID"), Replacement->SyncedState.LookAt.GetEntityId(),
        SecondTargetHandle.GetEntityId());
    TestEqual(TEXT("New shell resolves LookAt to the replacement target"), Replacement->ReplicatedLookAtActor.Get(),
        ReplacementTarget->GetOwner());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorDeterministicEvents, "LuauFlow.Actor.DeterministicEventProducerKeys", ActorTestFlags)

bool FLuauFlowActorDeterministicEvents::RunTest(const FString&)
{
    const FActorTestScript Script(TEXT(R"lua(
local boot = require("@luauflow/boot")
local LF = require("@luauflow/core")
local HFSM = require("@luauflow/hfsm")
LF.name("ActorDeterministicSignal")
LF.name("ActorDeterministicJump")
HFSM.register(LF.name("@actor-test/Movement"), HFSM.define({
    name = "ActorEvents", initial = "Active", stateNames = {"Active"}, states = { Active = {
        eventNames = {"Signal", "Perceived"},
        on = {
            Signal = function(ctx, payload)
                assert(LF.requestDespawn(ctx, payload.Param))
            end,
            Perceived = function(ctx, payload)
                assert(payload.Gained and LF.requestDespawn(ctx, payload.Sense))
            end,
        },
    } },
}))
return boot
)lua"));
    FActorTestWorld World;
    if (!TestTrue(TEXT("Boot deterministic runtime with external entity creation"),
            Script.bSaved && World.Boot(&Script, true, false, true)))
    {
        return false;
    }
    ULuauFlowComponent* Component = World.SpawnComponent();
    const auto Executor = MakeShared<FTestExecutor>(*World.Flow);
    const FLuauFlowHandle Handle = World.Actors->CreateLogicalEntity(MovementModule, 0, Executor);
    if (!TestTrue(TEXT("Bind the external entity"), Component->AttachToLogicalEntity(Handle)) ||
        !TestTrue(TEXT("Spawn the entity in Luau"), World.Driver.Step()))
    {
        return false;
    }

    using lf::BufferStatus;
    using lf::ProducerDomain;
    using lf::ProducerKey;
    const FName SignalName(TEXT("ActorDeterministicSignal"));
    const FName CommandName(TEXT("ActorDeterministicJump"));
    TestEqual(TEXT("Signal without a producer key"), Component->PostSignal(SignalName, 11), BufferStatus::InvalidProducerKey);
    TestEqual(TEXT("Perceived without a producer key"), Component->PostPerceived(nullptr, 12, true), BufferStatus::InvalidProducerKey);
    TestEqual(TEXT("Damaged without a producer key"), Component->PostDamaged(nullptr, 1, NAME_None), BufferStatus::InvalidProducerKey);
    TestEqual(TEXT("InputCommand without a producer key"), Component->PostInputCommand(CommandName, FVector::ZeroVector, true),
        BufferStatus::InvalidProducerKey);

    TestEqual(TEXT("Signal accepts a later producer sequence first"), Component->PostSignal(SignalName, 13, nullptr,
        ProducerKey::Make(ProducerDomain::LockstepPlayerInput, 1, 3)), BufferStatus::Ok);
    TestEqual(TEXT("Signal accepts a valid producer key"), Component->PostSignal(SignalName, 11, nullptr,
        ProducerKey::Make(ProducerDomain::LockstepPlayerInput, 1, 1)), BufferStatus::Ok);
    TestEqual(TEXT("Perceived accepts a valid producer key"), Component->PostPerceived(nullptr, 12, true,
        ProducerKey::Make(ProducerDomain::LockstepPlayerInput, 1, 2)), BufferStatus::Ok);
    TestEqual(TEXT("Damaged reports unavailable CoreRealtime schema with a valid key"), Component->PostDamaged(nullptr,
        1, NAME_None, ProducerKey::Make(ProducerDomain::LockstepPlayerInput, 1, 4)), BufferStatus::InvalidSchema);
    TestEqual(TEXT("InputCommand reports unavailable CoreRealtime schema with a valid key"), Component->PostInputCommand(
        CommandName, FVector::ZeroVector, true, ProducerKey::Make(ProducerDomain::LockstepPlayerInput, 1, 5)),
        BufferStatus::InvalidSchema);

    TestTrue(TEXT("Deliver accepted events to Luau"), World.Driver.Step());
    TestEqual(TEXT("Luau handles valid events in message ID and producer sequence order"), Executor->Requests,
        (TArray<uint8>{12, 11, 13}));
    return true;
}

#if WITH_EDITOR
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorAnimSnapshot, "LuauFlow.Actor.AnimSnapshotParallel", ActorTestFlags)

bool FLuauFlowActorAnimSnapshot::RunTest(const FString&)
{
    const FActorTestScript Script(MirrorScript);
    FActorTestWorld Authority;
    FActorTestWorld Client(NM_Client);
    if (!TestTrue(TEXT("Boot presentation-enabled authority"), Script.bSaved && Authority.Boot(&Script, false, true)))
    {
        return false;
    }

    ULuauFlowComponent* Subject = Authority.SpawnComponent();
    ULuauFlowComponent* Target = Authority.SpawnComponent(FVector(12, 23, 34));
    Subject->bEnableSyncedStatePresentation = true;
    FActorTestWorld::StartComponent(*Subject, MirrorModule);
    FActorTestWorld::StartComponent(*Target, MirrorModule);
    TestTrue(TEXT("Initialize entities"), Authority.Driver.Step());
    Subject->PostSignal(TEXT("TrackTarget"), 3, Target->GetOwner());
    TestTrue(TEXT("Dispatch wire presentation"), Authority.Driver.Step());
    TestEqual(TEXT("Wire LookAt resolves to authority actor"), Subject->ReplicatedLookAtActor.Get(), Target->GetOwner());

    ULuauFlowComponent* ClientSubject = Client.SpawnComponent();
    ULuauFlowComponent* ClientTarget = Client.SpawnComponent(FVector(40, 50, 60));
    ClientSubject->bEnableSyncedStatePresentation = true;
    ClientSubject->SyncedState = Subject->SyncedState;
    ClientSubject->SyncedState.LookAt = {};

    const auto MakeAnim = [](ULuauFlowComponent* Owner)
    {
        USkeletalMeshComponent* Mesh = NewObject<USkeletalMeshComponent>(Owner->GetOwner());
        return NewObject<ULuauFlowAnimInstance>(Mesh);
    };
    ULuauFlowAnimInstance* ServerAnim = MakeAnim(Subject);
    ULuauFlowAnimInstance* ClientAnim = MakeAnim(ClientSubject);
    auto Evaluate = [](ULuauFlowAnimInstance* Anim)
    {
        return Async(EAsyncExecution::ThreadPool, [Anim]
        {
            Anim->NativeThreadSafeUpdateAnimation(0.016f);
            return !IsInGameThread();
        });
    };

    ServerAnim->CaptureAnimSnapshotOnGameThread();
    ClientAnim->CaptureAnimSnapshotOnGameThread();
    // The reference arrives after capture and remains invisible to the worker until the next snapshot.
    ClientSubject->ReplicatedLookAtActor = ClientTarget->GetOwner();
    TFuture<bool> ServerWork = Evaluate(ServerAnim);
    TFuture<bool> ClientWork = Evaluate(ClientAnim);
    TestTrue(TEXT("Authority evaluated off the game thread"), ServerWork.Get());
    TestTrue(TEXT("Client evaluated off the game thread"), ClientWork.Get());
    TestTrue(TEXT("Authority has valid target"), ServerAnim->bHasLookAt);
    TestEqual(TEXT("Authority resolves its own world's location"), ServerAnim->LookAtLocation, FVector(12, 23, 34));
    TestFalse(TEXT("Client worker only sees the earlier complete snapshot"), ClientAnim->bHasLookAt);

    ClientAnim->CaptureAnimSnapshotOnGameThread();
    ClientTarget->GetOwner()->SetActorLocation(FVector(100, 200, 300));
    TestTrue(TEXT("Client reevaluated asynchronously"), Evaluate(ClientAnim).Get());
    TestTrue(TEXT("Delayed reference becomes valid on next capture"), ClientAnim->bHasLookAt);
    TestEqual(TEXT("Snapshot preserves captured position"), ClientAnim->LookAtLocation, FVector(40, 50, 60));
    TestEqual(TEXT("Stance expanded"), ClientAnim->Stance, uint8{3});
    TestTrue(TEXT("Common Moving and Interacting flags expanded"), ClientAnim->bIsMoving && ClientAnim->bIsInteracting);
    TestFalse(TEXT("Absent Dead and Stunned flags remain clear"), ClientAnim->bIsDead || ClientAnim->bIsStunned);

    FLuauFlowHandle DetachedHandle;
    bool bHasState = false;
    FLuauFlowSyncedState DetachedState;
    Subject->DetachForMigration(DetachedHandle, bHasState, DetachedState);
    TestTrue(TEXT("Migration exports the presentation state"), bHasState);
    TestFalse(TEXT("Migration clears the old visual binding"), Subject->GetHandle().IsValid());
    TestTrue(TEXT("Migration detach leaves the native handle alive"),
        LuauFlow::ResolveHandle(*Authority.Flow, DetachedHandle.GetEntityId()).Handle.Raw == DetachedHandle.Raw);
    Subject->GetOwner()->Destroy();

    FLuauFlowHandle ReboundHandle;
    uint16 ReboundEpoch = 0;
    FLuauFlowActionTicket UnusedTicket;
    bool bIssuedTicket = false;
    if (!TestTrue(TEXT("Runtime rebinds the logical entity to a new Actor host"),
            Authority.Flow->Rebind(DetachedHandle, ELuauFlowHostType::Actor, 0, Core::MigrationHandoffPolicy::Cancel,
                ReboundHandle, ReboundEpoch, UnusedTicket, bIssuedTicket)))
    {
        return false;
    }
    ULuauFlowComponent* Replacement = Authority.SpawnComponent();
    Replacement->bEnableSyncedStatePresentation = true;
    Replacement->BindMigratedHandle(ReboundHandle, ReboundEpoch, &DetachedState);
    TestEqual(TEXT("Migration preserves the stable entity ID"), Replacement->GetHandle().GetEntityId(),
        DetachedHandle.GetEntityId());
    TestEqual(TEXT("Replacement records the authoritative new epoch"), Replacement->GetHostEpoch(), uint16{2});
    TestEqual(TEXT("Replacement restores presentation baseline"), Replacement->SyncedState.Stance, uint8{3});
    TestEqual(TEXT("Replacement resolves LookAt target"), Replacement->ReplicatedLookAtActor.Get(), Target->GetOwner());
    Target->GetOwner()->Destroy();
    TestTrue(TEXT("Target destruction clears the independently replicated reference"),
        Replacement->ReplicatedLookAtActor.IsExplicitlyNull());
    return true;
}
#endif

#endif
