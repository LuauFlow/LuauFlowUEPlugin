// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowDispatcher.h"
#include "Mass/EntityHandle.h"
#include "luauflow/generated/Core.buffer.gen.hpp"

struct FMassCommandBuffer;
struct FMassExecutionContext;
struct FMassEntityManager;
class FLuauFlowMassAccessRegistry;
class ULuauFlowMassSubsystem;

struct LUAUFLOWMASS_API FLuauFlowMassDispatchContext
{
    FMassEntityManager& EntityManager;
    FMassCommandBuffer& CommandBuffer;
    FMassExecutionContext* OptionalExecutionContext;
    const ULuauFlowMassSubsystem& Bindings;
    ULuauFlowSubsystem& Runtime;
};

class LUAUFLOWMASS_API ILuauFlowMassIntentExecutor
{
public:
    virtual ~ILuauFlowMassIntentExecutor() = default;
    // Called only at binding and migration boundaries, before accepting an action.
    virtual uint32 GetRequiredStagingShards() const { return 0; }
    virtual void RegisterFragmentAccess(FLuauFlowMassAccessRegistry& Registry) const = 0;
    virtual bool SupportsIntent(uint16 MessageId) const = 0;

    // Copy any payload or ticket needed after the call. A live logical entity can have no local entity.
    virtual bool ExecuteIntent(FLuauFlowMassDispatchContext& Context, FLuauFlowHandle LogicalHandle,
        FMassEntityHandle OptionalVisualEntity, const lf::MessageView& Message,
        const FLuauFlowActionTicket* OptionalTicket) = 0;
    virtual void CancelAction(FLuauFlowMassDispatchContext& Context, FLuauFlowHandle LogicalHandle,
        FMassEntityHandle OptionalVisualEntity, uint32 Token) = 0;
    // An observer can call this inside processing. Queue structural changes through Defer().
    virtual void OnEntityUnbinding(FMassEntityManager& EntityManager, FLuauFlowHandle LogicalHandle,
        FMassEntityHandle OptionalVisualEntity) = 0;
    virtual void HandleRequestDespawn(FLuauFlowMassDispatchContext& Context, FLuauFlowHandle LogicalHandle,
        FMassEntityHandle OptionalVisualEntity, uint8 Reason) = 0;

    virtual lf::gen::Core::MigrationHandoffPolicy GetMigrationHandoffPolicy(FMassEntityManager& EntityManager,
        FLuauFlowHandle LogicalHandle, FMassEntityHandle OptionalVisualEntity, uint32 ActiveToken) const
    {
        return lf::gen::Core::MigrationHandoffPolicy::Cancel;
    }

    // A true result promises to adopt the replacement ticket for ActiveToken. The query is read-only.
    virtual bool CanAcceptContinuedTicket(uint32 ActiveToken) const { return false; }
    // Adopt the replacement credential after the migrated entity is bound.
    virtual void OnMigrationTicketIssued(FMassEntityManager& EntityManager, FMassEntityHandle Entity,
        const FLuauFlowActionTicket& NewTicket) {}
};
