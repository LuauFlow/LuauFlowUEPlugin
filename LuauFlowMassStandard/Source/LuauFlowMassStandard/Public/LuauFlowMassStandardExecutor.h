// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowMassIntentExecutor.h"

class LUAUFLOWMASSSTANDARD_API FLuauFlowMassStandardMoveExecutor final : public ILuauFlowMassIntentExecutor
{
public:
    // Set this ExecutorId on the matching UMassLuauFlowTrait.
    static FName GetExecutorId();
    uint32 GetRequiredStagingShards() const override;

    void RegisterFragmentAccess(FLuauFlowMassAccessRegistry& Registry) const override;
    bool SupportsIntent(uint16 MessageId) const override;
    bool ExecuteIntent(FLuauFlowMassDispatchContext& Context, FLuauFlowHandle LogicalHandle,
        FMassEntityHandle VisualEntity, const lf::MessageView& Message,
        const FLuauFlowActionTicket* Ticket) override;
    void CancelAction(FLuauFlowMassDispatchContext& Context, FLuauFlowHandle LogicalHandle,
        FMassEntityHandle VisualEntity, uint32 Token) override;
    void OnEntityUnbinding(FMassEntityManager& EntityManager, FLuauFlowHandle LogicalHandle,
        FMassEntityHandle VisualEntity) override;
    void HandleRequestDespawn(FLuauFlowMassDispatchContext& Context, FLuauFlowHandle LogicalHandle,
        FMassEntityHandle VisualEntity, uint8 Reason) override;
};
