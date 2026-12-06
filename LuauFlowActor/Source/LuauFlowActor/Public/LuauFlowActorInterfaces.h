// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowDispatcher.h"
#include "luauflow/generated/Core.buffer.gen.hpp"

class ULuauFlowComponent;

class LUAUFLOWACTOR_API ILuauFlowActorIntentExecutor
{
public:
    virtual ~ILuauFlowActorIntentExecutor() = default;

    virtual bool SupportsIntent(uint16 MessageId) const = 0;

    // Copy any needed payload values and the ticket before returning. A logical entity may have no visual component.
    virtual bool ExecuteIntent(FLuauFlowHandle LogicalHandle, ULuauFlowComponent* OptionalComponent,
        const lf::MessageView& Msg, const FLuauFlowActionTicket* OptionalTicket) = 0;

    virtual void CancelAction(FLuauFlowHandle LogicalHandle, ULuauFlowComponent* OptionalComponent, uint32 Token) = 0;
    virtual void OnEntityUnbinding(FLuauFlowHandle LogicalHandle, ULuauFlowComponent* OptionalComponent) = 0;

    virtual lf::gen::Core::MigrationHandoffPolicy GetMigrationHandoffPolicy(
        FLuauFlowHandle LogicalHandle, ULuauFlowComponent* OptionalComponent, uint32 ActiveToken) const
    {
        return lf::gen::Core::MigrationHandoffPolicy::Cancel;
    }

    // A true result promises to adopt the replacement ticket for ActiveToken. The query is read-only.
    virtual bool CanAcceptContinuedTicket(uint32 ActiveToken) const { return false; }
    virtual void NotifyMigrationTicketIssued(ULuauFlowComponent* Component,
        const FLuauFlowActionTicket& NewTicket) {}

    // Project implementations may receive this request more than once before actual unbinding.
    virtual void HandleRequestDespawn(FLuauFlowHandle LogicalHandle, ULuauFlowComponent* OptionalComponent,
        uint8 Reason) = 0;
};

class LUAUFLOWACTOR_API ILuauFlowActorQueryProvider : public ILuauFlowQueryProvider
{
};

DECLARE_DELEGATE_RetVal_OneParam(TSharedPtr<ILuauFlowActorIntentExecutor>, FLuauFlowActorExecutorFactory,
    ULuauFlowComponent&);
